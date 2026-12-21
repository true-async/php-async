--TEST--
A wait for any child leaves the children of exec() and proc_close() to them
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
use function Async\timeout;

$waits = [
    'pcntl_wait' => fn () => pcntl_wait($status),
    'pcntl_waitpid' => fn () => pcntl_waitpid(0, $status),
    'pcntl_waitid' => function () {
        pcntl_waitid(P_ALL, null, $info, WEXITED);
        return $info['pid'];
    },
];

foreach ($waits as $name => $wait) {
    [$worker, $pid] = start_child(['sleep', '60']);
    $supervisor = spawn(function () use ($wait, $pid) {
        for ($foreign = 0; $wait() !== $pid; $foreign++);
        return $foreign;
    });

    // Work that blocks the thread: children exit while the reactor does not look.
    $done = false;
    for ($i = 0; $i < 3; $i++) {
        spawn(function () use (&$done) {
            while (!$done) {
                usleep(1000);
                for ($end = hrtime(true) + 20_000_000; hrtime(true) < $end;);
            }
        });
    }

    $codes = [];
    for ($i = 0; $i < 15; $i++) {
        $codes[] = await(spawn(function () {
            exec('sleep 0.03; exit 7', $output, $code);
            return $code;
        }), timeout(5000));
        $codes[] = await(spawn(fn () => proc_close(start_child(['sh', '-c', 'sleep 0.03; exit 7'])[0])), timeout(5000));
    }

    $done = true;
    proc_terminate($worker, SIGKILL);
    echo "$name: ", json_encode(array_count_values($codes)), ', foreign: ', await($supervisor), "\n";
}
?>
--EXPECT--
pcntl_wait: {"7":30}, foreign: 0
pcntl_waitpid: {"7":30}, foreign: 0
pcntl_waitid: {"7":30}, foreign: 0
