--TEST--
pcntl_wait(), pcntl_waitpid() of a group and pcntl_waitid() suspend only their coroutine
--SKIPIF--
<?php
if (!function_exists("pcntl_waitpid")) echo "skip pcntl required";
if (!function_exists("posix_getpgrp")) echo "skip posix required";
?>
--FILE--
<?php

require __DIR__ . '/common.inc';

$waits = [
    'pcntl_wait' => function ($pid) {
        $result = pcntl_wait($status, 0, $rusage);
        return $result === $pid && pcntl_wexitstatus($status) === 3 && $rusage !== [];
    },
    'pid -1' => fn ($pid) => pcntl_waitpid(-1, $status) === $pid && pcntl_wexitstatus($status) === 3,
    'pid 0' => fn ($pid) => pcntl_waitpid(0, $status) === $pid && pcntl_wexitstatus($status) === 3,
    'group' => fn ($pid) => pcntl_waitpid(-posix_getpgrp(), $status) === $pid && pcntl_wexitstatus($status) === 3,
];

if (function_exists('pcntl_waitid')) {
    $waits['pcntl_waitid'] = fn ($pid) => pcntl_waitid(P_PID, $pid, $info, WEXITED, $rusage)
        && $info['pid'] === $pid && $info['status'] === 3;
}

foreach ($waits as $name => $wait) {
    [$process, $pid] = start_child(['sh', '-c', 'sleep 0.2; exit 3']);
    [$result, $ticks] = ticks_during(fn () => $wait($pid));
    if ($result !== true || $ticks < 5) {
        echo "$name: ", var_export($result, true), ", $ticks ticks\n";
    }
}

[$result] = ticks_during(fn () => [pcntl_wait($status), pcntl_get_last_error() === PCNTL_ECHILD]);
echo json_encode($result), "\n";
?>
--EXPECT--
[-1,true]
