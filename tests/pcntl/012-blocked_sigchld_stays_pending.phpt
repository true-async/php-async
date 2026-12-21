--TEST--
A suspended wait does not drop a blocked SIGCHLD that is pending
--SKIPIF--
<?php
if (!function_exists("pcntl_sigtimedwait")) echo "skip pcntl_sigtimedwait() required";
?>
--FILE--
<?php

require __DIR__ . '/common.inc';

pcntl_sigprocmask(SIG_BLOCK, [SIGCHLD]);
[$process, $pid] = start_child(['sleep', '0.2']);

[$result] = ticks_during(function () use ($pid) {
    $waited = pcntl_waitpid($pid, $status) === $pid;
    return [$waited, pcntl_sigtimedwait([SIGCHLD], $info, 2) === SIGCHLD, $info['pid'] === $pid];
});
echo json_encode($result), "\n";
?>
--EXPECT--
[true,true,true]
