--TEST--
A cancelled proc_close() ends at once after another child's SIGCHLD interrupted the wait
--SKIPIF--
<?php
if (PHP_OS_FAMILY === 'Windows') echo "skip Unix-only test";
?>
--FILE--
<?php

use function Async\spawn;
use function Async\await;
use function Async\delay;

// The short child exits while the long one is awaited: its SIGCHLD interrupts the reactor's wait.
$short = proc_open(['sleep', '0.05'], [], $pipes);

$waiter = spawn(function () {
    $null = ['file', '/dev/null', 'w'];
    $long = proc_open(['sleep', '2'], [0 => ['file', '/dev/null', 'r'], 1 => $null, 2 => $null], $pipes);
    try {
        proc_close($long);
    } catch (Async\AsyncCancellation $e) {
        echo "proc_close() cancelled\n";
    }
});

delay(200);
$start = hrtime(true);
$waiter->cancel();
await($waiter);
$ms = intdiv(hrtime(true) - $start, 1000000);
echo $ms < 500 ? "cancel ends at once\n" : "cancel took {$ms} ms\n";

proc_close($short);
?>
--EXPECT--
proc_close() cancelled
cancel ends at once
