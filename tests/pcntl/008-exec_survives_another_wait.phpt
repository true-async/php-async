--TEST--
exec() ends although another wait for a child ended first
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

// The first wait takes SIGCHLD, exec() watches it too, and the first wait then lets it go.
foreach (['proc_close' => fn ($process, $pid) => proc_close($process), 'pcntl_waitpid' => fn ($process, $pid) => pcntl_waitpid($pid, $status)] as $name => $wait) {
    [$process, $pid] = start_child(['sleep', '0.2']);
    $first = spawn(fn () => $wait($process, $pid));
    $second = spawn(function () {
        delay(50);
        exec('sleep 0.4; echo done; exit 2', $output, $code);
        return "$output[0] $code";
    });
    await($first);
    echo "$name: ", await(Async\spawn(fn () => await($second, Async\timeout(5000)))), "\n";
}
?>
--EXPECT--
proc_close: done 2
pcntl_waitpid: done 2
