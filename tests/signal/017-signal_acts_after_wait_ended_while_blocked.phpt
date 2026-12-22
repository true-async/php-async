--TEST--
Async\signal(): a signal kills the process again after its wait ended while the signal was blocked
--SKIPIF--
<?php
if (PHP_OS_FAMILY === 'Windows') echo "skip Unix-only test";
if (!function_exists('pcntl_sigprocmask')) echo "skip pcntl_sigprocmask() required";
?>
--EXTENSIONS--
pcntl
posix
--FILE--
<?php

use Async\Signal;
use function Async\spawn;
use function Async\await;
use function Async\signal;
use function Async\delay;

$cases = [
    // A pcntl handler runs with every signal blocked.
    'cancelled in a pcntl handler' => function () {
        $state = new Async\FutureState();
        $stop = (new Async\Future($state))->ignore();
        pcntl_async_signals(true);
        pcntl_signal(SIGUSR1, fn () => $state->complete(null));
        spawn(function () {
            delay(20);
            posix_kill(getmypid(), SIGUSR1);
        });
        await(signal(Signal::SIGTERM, $stop));
    },
    'cancelled while blocked with pcntl_sigprocmask()' => function () {
        $state = new Async\FutureState();
        $stop = (new Async\Future($state))->ignore();
        spawn(function () use ($state) {
            delay(20);
            pcntl_sigprocmask(SIG_BLOCK, [SIGTERM]);
            $state->complete(null);
            pcntl_sigprocmask(SIG_UNBLOCK, [SIGTERM]);
        });
        await(signal(Signal::SIGTERM, $stop));
    },
];

foreach ($cases as $name => $case) {
    $pid = pcntl_fork();
    if ($pid === 0) {
        try {
            $case();
        } catch (Async\AsyncCancellation) {
        }
        delay(20);
        posix_kill(getmypid(), SIGTERM);
        delay(200);
        exit(0);
    }
    pcntl_waitpid($pid, $status);
    echo "$name: ", pcntl_wifsignaled($status) && pcntl_wtermsig($status) === SIGTERM ? 'killed' : 'swallowed', "\n";
}
?>
--EXPECT--
cancelled in a pcntl handler: killed
cancelled while blocked with pcntl_sigprocmask(): killed
