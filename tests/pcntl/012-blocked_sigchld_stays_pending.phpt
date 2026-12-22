--TEST--
A suspended wait does not drop a blocked SIGCHLD that is pending
--SKIPIF--
<?php
if (!function_exists("pcntl_sigtimedwait")) die("skip pcntl_sigtimedwait() required");
// Elsewhere waitpid() may take the pending SIGCHLD of its child away.
if (PHP_OS_FAMILY !== "Linux") die("skip Linux only");
ob_start();
phpinfo(INFO_GENERAL);
// Without them the reactor cannot keep a signal: it would not see a later pcntl_signal().
if (!str_contains(ob_get_clean(), "Zend Signal Handling => enabled")) echo "skip Zend signals required";
?>
--FILE--
<?php

require __DIR__ . '/common.inc';

use function Async\spawn;
use function Async\await;
use function Async\delay;

pcntl_sigprocmask(SIG_BLOCK, [SIGCHLD]);
[$process, $pid] = start_child(['sleep', '0.2']);

[$result] = ticks_during(function () use ($pid) {
    $waited = pcntl_waitpid($pid, $status) === $pid;
    return [$waited, pcntl_sigtimedwait([SIGCHLD], $info, 2) === SIGCHLD, $info['pid'] === $pid];
});
echo json_encode($result), "\n";
pcntl_sigprocmask(SIG_UNBLOCK, [SIGCHLD]);

// Blocked while another coroutine already waits: the end of its wait must not drop the signal.
foreach (['pcntl_waitpid', 'proc_close'] as $wait) {
    [$long, $long_pid] = start_child(['sleep', '60']);
    $waiter = spawn(fn () => $wait === 'proc_close' ? proc_close($long) : pcntl_waitpid($long_pid, $status));
    delay(20);
    pcntl_sigprocmask(SIG_BLOCK, [SIGCHLD]);
    [$process, $pid] = start_child(['true']);
    delay(200);
    $waiter->cancel();
    try {
        await($waiter);
    } catch (Async\AsyncCancellation) {
    }
    echo "$wait: ", json_encode(pcntl_sigtimedwait([SIGCHLD], $info, 2) === SIGCHLD), "\n";
    pcntl_sigprocmask(SIG_UNBLOCK, [SIGCHLD]);
    posix_kill($long_pid, SIGKILL);
    pcntl_waitpid($long_pid, $status);
    pcntl_waitpid($pid, $status);
}
?>
--EXPECT--
[true,true,true]
pcntl_waitpid: true
proc_close: true
