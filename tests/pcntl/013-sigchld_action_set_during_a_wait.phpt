--TEST--
A SIGCHLD handler or SIG_IGN set during a wait takes full effect after it
--SKIPIF--
<?php
if (!function_exists("pcntl_waitpid")) echo "skip pcntl required";
ob_start();
phpinfo(INFO_GENERAL);
// Without them the reactor cannot hand a signal back to pcntl.
if (!str_contains(ob_get_clean(), "Zend Signal Handling => enabled")) echo "skip Zend signals required";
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

$from = null;
$handler = function ($signo, $info) use (&$from) {
    $from = $info['pid'];
};
during_a_wait(fn () => pcntl_signal(SIGCHLD, $handler));
[$process, $pid] = start_child(['true']);
delay(200);
echo $from === $pid ? "handler got the pid\n" : "handler got " . var_export($from, true) . "\n";
pcntl_waitpid($pid, $status);

pcntl_signal(SIGCHLD, SIG_DFL);
during_a_wait(fn () => pcntl_signal(SIGCHLD, SIG_IGN));
[$process, $pid] = start_child(['true']);
delay(200);
var_dump(pcntl_waitpid($pid, $status, WNOHANG));
pcntl_signal(SIGCHLD, SIG_DFL);

// SIG_IGN, set while exec() runs too, waits for the end of exec().
$exec = spawn(fn () => exec('sleep 0.4'));
during_a_wait(fn () => pcntl_signal(SIGCHLD, SIG_IGN));
await($exec);
[$process, $pid] = start_child(['true']);
delay(200);
var_dump(pcntl_waitpid($pid, $status, WNOHANG));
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
delay(200);
echo "handler calls: $calls\n";
?>
--EXPECT--
handler got the pid
int(-1)
int(-1)
handler calls: 1
