--TEST--
Cancelling a coroutine in pcntl_waitpid() ends the wait and leaves the child to be waited for
--SKIPIF--
<?php
if (!function_exists("pcntl_waitpid")) echo "skip pcntl required";
?>
--FILE--
<?php

require __DIR__ . '/common.inc';

[$process, $pid] = start_child(['sh', '-c', 'sleep 0.5; exit 4']);

$status = 'untouched';
$waiter = Async\spawn(function () use ($pid, &$status) {
    pcntl_waitpid($pid, $status);
    echo "not reached\n";
});

Async\delay(50);
$start = hrtime(true);
$waiter->cancel();
try {
    Async\await($waiter);
} catch (Async\AsyncCancellation $e) {
    echo "cancelled\n";
}
echo hrtime(true) - $start < 200_000_000 ? "at once\n" : "waited\n";
var_dump($status);

var_dump(pcntl_waitpid($pid, $status) === $pid, pcntl_wexitstatus($status));
?>
--EXPECT--
cancelled
at once
string(9) "untouched"
bool(true)
int(4)
